#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <climits>
#include <cstdio>
#include <cstring>
#include <thread>
#include <type_traits>
#include <vector>

#include "broker.h"
#include "test_frames.h"
#include "../../platform/clock.h"
#include "../../platform/fs.h"
#include "../../platform/log.h"

#include <unistd.h>

#ifdef __PS4__
#include <pthread.h>
#include <orbis/libkernel.h>
#include <orbis/Sysmodule.h>
#endif

namespace hwdec {

    const Shape PLAYBACK_SHAPE = {"playback 1080p, 16 reference frames", MAX_WIDTH, MAX_HEIGHT, 100, MAX_LEVEL, 16, false};

    namespace {

        // wall-clock seconds: clockx::monotonic (std::chrono::steady_clock is process CPU time on the PS4, so a
        // timeout or a measurement based on it would hardly advance while the threads wait)
        double nowSeconds() {
            return clockx::monotonic();
        }

        // a pause in short timed waits (the hardware-proven pattern of network/http.cpp: no this_thread::sleep_for)
        void pauseSeconds(double seconds) {
            double until = nowSeconds() + seconds;
            std::mutex m;
            std::condition_variable cv;
            std::unique_lock<std::mutex> lock(m);
            while (nowSeconds() < until) {
                cv.wait_for(lock, std::chrono::milliseconds(10));
            }
        }

        std::string hex(int32_t rc) {
            char b[16];
            snprintf(b, sizeof(b), "0x%08x", (unsigned) rc);
            return b;
        }

        // The crash guard's file (Broker::setMarkerPath). It exists while hardware decoder work is under way (a
        // stream, the self-test, the probe, the exit) and holds the native step being run: written and synced to
        // disk BEFORE each native step, so a crash inside a native call leaves that step for the next start (App).
        // The same line goes to the log (flushed per line). HWDEC-1-FIX1 wrote its marker only after the decoder
        // existed, so a crash while creating it left nothing and the next start kept hardware decoding on.
        std::mutex g_markLock;
        std::string g_markPath;
        std::string g_markPrefix;   // the steps' context (Impl::prefix), also for steps written by the native functions
        bool g_markWarned = false;

        bool writeSynced(const std::string &path, const std::string &text) {
            FILE *f = fopen(path.c_str(), "wb");
            if (f == nullptr) {
                return false;
            }
            bool ok = fwrite(text.data(), 1, text.size(), f) == text.size() && fflush(f) == 0 && fsync(fileno(f)) == 0;
            return fclose(f) == 0 && ok;
        }

        void markStep(const std::string &step) {
            std::lock_guard<std::mutex> l(g_markLock);
            std::string line = g_markPrefix + step;
            LOG_I("hwdec", "step: %s", line.c_str());
            if (!g_markPath.empty() && !writeSynced(g_markPath, line + "\n") && !g_markWarned) {
                g_markWarned = true;
                LOG_W("hwdec", "crash guard file not written: %s", g_markPath.c_str());
            }
        }

        void clearSteps() {
            std::lock_guard<std::mutex> l(g_markLock);
            if (!g_markPath.empty()) {
                fs::removeFile(g_markPath);
            }
        }

        // One thread for every native call, with a large stack. run() waits for the call under a watchdog; a call that
        // does not return in time leaves the worker stuck: it is never given anything again.
        class Worker {
        public:
            static constexpr size_t STACK_BYTES = 8u << 20;

            ~Worker() {
                {
                    std::lock_guard<std::mutex> l(m);
                    quit = true;
                }
                cv.notify_all();
                if (!started) {
                    return;
                }
                if (isStuck && !idle()) {
#ifdef __PS4__
                    pthread_detach(thread);
#else
                    thread.detach();
#endif
                    return;
                }
#ifdef __PS4__
                pthread_join(thread, nullptr);
#else
                thread.join();
#endif
            }

            bool stuck() const { return isStuck; }

            // no call is running (a stuck call may have ended since)
            bool idle() {
                std::lock_guard<std::mutex> l(m);
                return finished >= posted;
            }

            bool run(std::function<void()> fn, double seconds) {
                std::unique_lock<std::mutex> l(m);
                if (isStuck || !start()) {
                    return false;
                }
                job = std::move(fn);
                uint64_t ticket = ++posted;
                cv.notify_all();
                // the worker's notify ends each short wait at once; the deadline is wall-clock time
                double deadline = nowSeconds() + seconds;
                while (finished < ticket) {
                    if (nowSeconds() >= deadline) {
                        isStuck = true;
                        return false;
                    }
                    doneCv.wait_for(l, std::chrono::milliseconds(25));
                }
                return true;
            }

        private:
            bool start() {
                if (started) {
                    return true;
                }
#ifdef __PS4__
                pthread_attr_t attr;
                pthread_attr_init(&attr);
                pthread_attr_setstacksize(&attr, STACK_BYTES);
                int rc = pthread_create(&thread, &attr, &Worker::entry, this);
                pthread_attr_destroy(&attr);
                if (rc != 0) {
                    LOG_E("hwdec", "decoder thread not started: %d", rc);
                    return false;
                }
#else
                thread = std::thread([this] { loop(); });
#endif
                started = true;
                return true;
            }

#ifdef __PS4__
            static void *entry(void *self) {
                static_cast<Worker *>(self)->loop();
                return nullptr;
            }
#endif

            void loop() {
                std::unique_lock<std::mutex> l(m);
                while (!quit) {
                    cv.wait(l, [&] { return quit || posted > finished; });
                    if (quit) {
                        return;
                    }
                    std::function<void()> fn = std::move(job);
                    job = nullptr;
                    l.unlock();
                    fn();   // the native call, outside the lock
                    fn = nullptr;
                    l.lock();
                    finished++;
                    doneCv.notify_all();
                }
            }

            std::mutex m;
            std::condition_variable cv;
            std::condition_variable doneCv;
            std::function<void()> job;
            uint64_t posted = 0;
            uint64_t finished = 0;
            bool quit = false;
            bool started = false;
            std::atomic<bool> isStuck{false};
#ifdef __PS4__
            pthread_t thread{};
#else
            std::thread thread;
#endif
        };

        struct Block {
            void *p = nullptr;
            size_t size = 0;
        };

        enum class Buf {
            Free,       // ours: may be offered
            Decoder,    // offered and accepted: the decoder may write into it
            Ready       // holds a decoded picture to copy
        };
    }

    struct Broker::Impl {
        mutable std::mutex lock;   // the fields read by status() and the session fields
        std::mutex calls;          // one bridge call at a time
        bool built = false;
        bool enabled = false;
        bool disabled = false;     // a fault in this run: software only until the app restarts
        Reason disabledBy = Reason::None;
        bool markerWritten = false;   // the crash guard's file exists (mark)
        std::string prefix;           // the context of the steps ("session 3: ", "self-test ...: ", "probe: ")
        double callTimeout = 2.5;
        double setupTimeout = 6.0;

        Api api;
        int moduleHandle = -1;   // the self-test's stages 1 and 2
        bool apiReady = false;
        bool testApi = false;
        Worker *worker = nullptr;   // leaked when stuck (the thread may still run inside a native call)

        // the native decoder (created once, for `shape`)
        Shape shape = PLAYBACK_SHAPE;
        struct Setup {
            vd2::ComputeMemoryInfo cm{};
            vd2::DecoderConfigInfo cfg{};
            vd2::DecoderMemoryInfo mem{};     // the needs queried without a queue (what is allocated)
            vd2::DecoderMemoryInfo again{};   // the needs queried with the queue (what CreateDecoder is given)
            int32_t rc = 0;
            void *queue = nullptr;
            void *decoder = nullptr;
        };
        std::shared_ptr<Setup> setup;   // the native calls' arguments: kept (a stuck call may still write them)
        bool created = false;
        void *queue = nullptr;
        void *decoder = nullptr;
        Block compute, cpu, gpu, cpuGpu;
        Block inputs[INPUTS];
        Block outputs[OUTPUTS];
        Buf state[OUTPUTS] = {};
        size_t frameSize = 0;
        int nextInput = 0;
        int nextOutput = 0;

        // the session (one stream)
        int session = -1;
        int sessionCounter = 0;
        Traits traits;
        bool waitingKey = true;
        bool fresh = true;           // the decoder holds nothing (just created / reset)
        PtsQueue pts;
        int ready = -1;              // the output buffer holding the picture to copy
        vd2::OutputInfo readyInfo{};
        Picture readyPicture;
        int errorFrames = 0;
        Reason sessionFault = Reason::None;

        // the self-test (testBegin / testStep)
        bool testRan = false;      // hardware playback stays off for the rest of this run
        bool testActive = false;
        int testNext = 0;          // the next stage
        int testFrame = 0;         // testframes::FRAMES index
        int testSession = -1;
        bool testHavePicture = false;
        Picture testPicture;

        Status st;
        double decodeTotalMs = 0;
        double copyTotalMs = 0;
        uint64_t copies = 0;
        uint64_t decodeCalls = 0;

        void disable(Reason r, const std::string &detail) {
            if (!disabled) {
                LOG_E("hwdec", "hardware decoding stopped for this run: %s%s%s", reasonText(r),
                      detail.empty() ? "" : ": ", detail.c_str());
                if (markerWritten && r != Reason::Timeout) {
                    // the native state is uncertain until the app exits cleanly (a stuck call keeps its own step)
                    mark(std::string("stopped after a fault: ") + reasonText(r) + (detail.empty() ? "" : ": " + detail));
                }
            }
            disabled = true;
            disabledBy = r;
            std::lock_guard<std::mutex> l(lock);
            st.lastReason = r;
        }

        // the next native step (the crash guard's file and the log); see markStep
        void mark(const std::string &step) {
            {
                std::lock_guard<std::mutex> l(g_markLock);
                g_markPrefix = prefix;
            }
            markStep(step);
            markerWritten = true;
        }

        void removeMarker() {
            if (markerWritten) {
                clearSteps();
            }
            markerWritten = false;
        }

        bool ensureApi(Reason &why, std::string &detail) {
            if (apiReady) {
                return true;
            }
            if (testApi) {
                apiReady = true;
                return true;
            }
            if (!loadNative(api, why, detail)) {
                return false;
            }
            apiReady = true;
            LOG_I("hwdec", "libSceVideodec2 ready (%s)", api.loadDetail.c_str());
            return true;
        }

        Worker &thread() {
            if (worker == nullptr) {
                worker = new Worker();
            }
            return *worker;
        }

        // runs a native step on the worker; false on a timeout (the run's hardware decoding stops). The step is
        // written to the crash guard's file first (`record` false: per-picture calls after the first few)
        bool call(const std::function<void()> &fn, double seconds, const char *what, bool record = true) {
            if (record) {
                mark(what);
            }
            if (!thread().run(fn, seconds)) {
                disable(Reason::Timeout, what);
                return false;
            }
            return true;
        }

        bool alloc(Block &b, size_t size, size_t align, bool garlic, const char *what, std::string &detail) {
            if (size == 0) {
                return true;
            }
            int32_t code = 0;
            size_t a = align < 0x4000 ? 0x4000 : align;
            mark(std::string("allocate ") + what + ": " + std::to_string(size) + " bytes, " + (garlic ? "garlic" : "onion")
                 + ", align " + std::to_string(a));
            b.p = api.allocate(size, a, garlic, &code);
            if (b.p == nullptr) {
                detail = std::string(what) + " " + std::to_string(size) + " bytes " + hex(code);
                return false;
            }
            b.size = size;
            return true;
        }

        // The decoder's configuration for `shape` (the values of XCloud4's hardware-proven decoder except the size,
        // profile, level and reference frames), with or without the compute queue.
        void configure(vd2::DecoderConfigInfo &cfg, void *q) const {
            cfg = vd2::DecoderConfigInfo();
            cfg.thisSize = sizeof(cfg);
            cfg.resourceType = vd2::RESOURCE_TYPE_COMPUTE;
            cfg.codecType = vd2::CODEC_AVC;
            cfg.profile = (uint32_t) shape.profile;
            cfg.maxLevel = (uint32_t) shape.level;
            cfg.maxFrameWidth = shape.width;
            cfg.maxFrameHeight = shape.height;
            cfg.maxDpbFrameCount = shape.dpbFrames;
            cfg.decodePipelineDepth = 1;       // one access unit in flight: Decode returns with the work done
            cfg.computeQueue = q;
            // the decoder's own threads: the six application cores, the default FIFO priority (XCloud4's values)
            cfg.cpuAffinityMask = 0x3f;
            cfg.cpuThreadPriority = 700;
            cfg.optimizeProgressiveVideo = true;
            cfg.checkMemoryType = false;
        }

        // The decoder is created in four steps (the self-test runs them one at a time, playback one after the other):
        // the needs (queries only), all the memory, the compute queue, the decoder. Nothing is freed once the queue
        // or the decoder may have used it.

        // 1/4: what the compute queue and the decoder need (no memory, no queue: the probe's queries)
        bool queryNeeds(Reason &why, std::string &detail) {
            setup = std::make_shared<Setup>();
            auto s = setup;
            s->cm.thisSize = sizeof(s->cm);
            Api a = api;
            if (!call([s, a] { s->rc = a.queryComputeMemoryInfo(&s->cm); }, setupTimeout, "QueryComputeMemoryInfo")) {
                why = Reason::Timeout;
                return false;
            }
            if (s->rc != 0 || s->cm.cpuGpuMemorySize == 0 || s->cm.cpuGpuMemorySize > (64u << 20)) {
                why = Reason::ComputeQueueFailed;
                detail = "QueryComputeMemoryInfo " + hex(s->rc) + " " + std::to_string(s->cm.cpuGpuMemorySize);
                return false;
            }
            configure(s->cfg, nullptr);
            s->mem.thisSize = sizeof(s->mem);
            if (!call([s, a] { s->rc = a.queryDecoderMemoryInfo(&s->cfg, &s->mem); }, setupTimeout,
                      "QueryDecoderMemoryInfo")) {
                why = Reason::Timeout;
                return false;
            }
            const size_t limit = 160u << 20;
            uint32_t align = s->mem.frameBufferAlignment;
            if (s->rc != 0 || s->mem.cpuMemorySize > limit || s->mem.gpuMemorySize > limit
                || s->mem.cpuGpuMemorySize > limit || s->mem.maxFrameBufferSize == 0
                || s->mem.maxFrameBufferSize > (16u << 20) || align > 0x200000 || (align & (align - 1)) != 0) {
                why = Reason::CreateFailed;
                detail = "QueryDecoderMemoryInfo " + hex(s->rc) + " cpu " + std::to_string(s->mem.cpuMemorySize)
                         + " gpu " + std::to_string(s->mem.gpuMemorySize) + " frame "
                         + std::to_string(s->mem.maxFrameBufferSize) + " align " + std::to_string(align);
                return false;
            }
            LOG_I("hwdec", "decoder needs cpu %zu, gpu %zu, shared %zu bytes, frames of %zu bytes (align %u), "
                           "compute %zu (%s: up to %dx%d, profile %d, level %d, %d reference frames)",
                  s->mem.cpuMemorySize, s->mem.gpuMemorySize, s->mem.cpuGpuMemorySize, s->mem.maxFrameBufferSize,
                  s->mem.frameBufferAlignment, s->cm.cpuGpuMemorySize, shape.name, shape.width, shape.height,
                  shape.profile, shape.level, shape.dpbFrames);
            return true;
        }

        // 2/4: every block (CPU-side memory onion, the decoder's GPU memory garlic, the pictures per `shape`)
        bool allocateAll(Reason &why, std::string &detail) {
            auto s = setup;
            bool ok = alloc(compute, s->cm.cpuGpuMemorySize, 0x4000, false, "compute queue memory", detail)
                      && alloc(cpu, s->mem.cpuMemorySize, 0x4000, false, "decoder cpu memory", detail)
                      && alloc(gpu, s->mem.gpuMemorySize, 0x4000, true, "decoder gpu memory", detail)
                      && alloc(cpuGpu, s->mem.cpuGpuMemorySize, 0x4000, false, "decoder shared memory", detail);
            for (int i = 0; ok && i < INPUTS; i++) {
                ok = alloc(inputs[i], MAX_AU_BYTES, 0x4000, false, "input buffer", detail);
            }
            for (int i = 0; ok && i < OUTPUTS; i++) {
                ok = alloc(outputs[i], s->mem.maxFrameBufferSize, s->mem.frameBufferAlignment, shape.garlicPictures,
                           "picture buffer", detail);
            }
            if (!ok) {
                why = Reason::MemoryFailed;
                return false;
            }
            frameSize = s->mem.maxFrameBufferSize;
            s->cm.pCpuGpuMemory = compute.p;
            return true;
        }

        // 3/4: the compute queue (its memory exists)
        bool makeQueue(Reason &why, std::string &detail) {
            auto s = setup;
            Api a = api;
            vd2::ComputeConfigInfo cc{};
            cc.thisSize = sizeof(cc);
            if (!call([s, a, cc] { s->rc = a.allocateComputeQueue(&cc, &s->cm, &s->queue); }, setupTimeout,
                      "AllocateComputeQueue")) {
                why = Reason::Timeout;
                return false;
            }
            if (s->rc != 0 || s->queue == nullptr) {
                why = Reason::ComputeQueueFailed;
                detail = "AllocateComputeQueue " + hex(s->rc);
                return false;   // (the compute memory stays allocated: the queue may have looked at it)
            }
            queue = s->queue;
            return true;
        }

        // 4/4: the needs again with the queue (must fit what was allocated), then the decoder
        bool makeDecoder(Reason &why, std::string &detail) {
            auto s = setup;
            Api a = api;
            configure(s->cfg, queue);
            s->again = vd2::DecoderMemoryInfo();
            s->again.thisSize = sizeof(s->again);
            if (!call([s, a] { s->rc = a.queryDecoderMemoryInfo(&s->cfg, &s->again); }, setupTimeout,
                      "QueryDecoderMemoryInfo with the queue")) {
                why = Reason::Timeout;
                return false;
            }
            const vd2::DecoderMemoryInfo &m = s->again;
            if (s->rc != 0 || m.cpuMemorySize > cpu.size || m.gpuMemorySize > gpu.size
                || m.cpuGpuMemorySize > cpuGpu.size || m.maxFrameBufferSize > frameSize || m.maxFrameBufferSize == 0
                || m.frameBufferAlignment > std::max<uint32_t>(s->mem.frameBufferAlignment, 0x4000)) {
                why = Reason::CreateFailed;
                detail = "QueryDecoderMemoryInfo with the queue " + hex(s->rc) + ": cpu " + std::to_string(m.cpuMemorySize)
                         + " gpu " + std::to_string(m.gpuMemorySize) + " shared " + std::to_string(m.cpuGpuMemorySize)
                         + " frame " + std::to_string(m.maxFrameBufferSize) + " (more than allocated)";
                releaseQueueBeforeDecoder();
                return false;
            }
            s->again.pCpuMemory = cpu.p;
            s->again.pGpuMemory = gpu.p;
            s->again.pCpuGpuMemory = cpuGpu.p;
            if (!call([s, a] { s->rc = a.createDecoder(&s->cfg, &s->again, &s->decoder); }, setupTimeout,
                      "CreateDecoder")) {
                why = Reason::Timeout;
                return false;
            }
            if (s->rc != 0 || s->decoder == nullptr) {
                why = Reason::CreateFailed;
                detail = "CreateDecoder " + hex(s->rc);
                if (s->rc == 0) {
                    return false;   // success without a handle: nothing can retire it, keep everything
                }
                releaseQueueBeforeDecoder();
                return false;
            }
            decoder = s->decoder;
            created = true;
            fresh = true;
            for (auto &b: state) {
                b = Buf::Free;
            }
            LOG_I("hwdec", "H.264 decoder created (%s: up to %dx%d, level %d, %d reference frames, %d picture buffers "
                           "in %s memory)", shape.name, shape.width, shape.height, shape.level, shape.dpbFrames, OUTPUTS,
                  shape.garlicPictures ? "garlic" : "onion");
            return true;
        }

        bool create(Reason &why, std::string &detail) {
            return queryNeeds(why, detail) && allocateAll(why, detail) && makeQueue(why, detail)
                   && makeDecoder(why, detail);
        }

        // a stream begins on the created (or reset) decoder
        void startSession(const Traits &t) {
            session = ++sessionCounter;
            traits = t;
            waitingKey = true;
            pts.clear();
            ready = -1;
            errorFrames = 0;
            copies = 0;
            copyTotalMs = 0;
            decodeTotalMs = 0;
            decodeCalls = 0;
            std::lock_guard<std::mutex> l(lock);
            st.active = true;
            st.sessions++;
            st.sessionPictures = 0;
            st.maxDecodeMs = 0;
            st.avgDecodeMs = 0;
            st.copyMs = 0;
            st.skipped = 0;
            st.lastReason = Reason::None;
        }

        // before a decoder exists the compute queue can be released (nothing was submitted to it)
        void releaseQueueBeforeDecoder() {
            if (queue == nullptr) {
                return;
            }
            auto rc = std::make_shared<int32_t>(0);
            void *q = queue;
            Api a = api;
            if (call([rc, a, q] { *rc = a.releaseComputeQueue(q); }, setupTimeout, "ReleaseComputeQueue") && *rc == 0) {
                queue = nullptr;
            }
        }

        bool resetDecoder() {
            if (fresh) {
                return true;
            }
            auto rc = std::make_shared<int32_t>(0);
            void *d = decoder;
            Api a = api;
            if (!call([rc, a, d] { *rc = a.reset(d); }, callTimeout, "Reset")) {
                return false;
            }
            if (*rc != 0) {
                disable(Reason::DecodeError, "Reset " + hex(*rc));
                return false;
            }
            for (auto &b: state) {
                b = Buf::Free;   // a successful Reset returns every buffer
            }
            ready = -1;
            fresh = true;
            std::lock_guard<std::mutex> l(lock);
            st.resets++;
            return true;
        }

        int freeOutput() {
            for (int k = 0; k < OUTPUTS; k++) {
                int i = (nextOutput + k) % OUTPUTS;
                if (state[i] == Buf::Free) {
                    nextOutput = (i + 1) % OUTPUTS;
                    return i;
                }
            }
            return -1;
        }

        // the picture of a Decode / Flush call (offered: the buffer offered to that call): 1 ready, 0 none, < 0 the
        // run's hardware decoding stopped
        int takeOutput(const vd2::OutputInfo &o, int offered, Picture &out) {
            if (!o.isValid) {
                return 0;
            }
            int j = -1;
            for (int i = 0; i < OUTPUTS; i++) {
                if (outputs[i].p == o.pFrameBuffer && (state[i] == Buf::Decoder || i == offered)) {
                    j = i;
                }
            }
            if (j < 0) {
                disable(Reason::CopyFailed, "a picture in a buffer the decoder did not hold");
                return -1;
            }
            int64_t ts = INT64_MIN;
            if (o.isErrorFrame) {
                state[j] = Buf::Free;
                pts.popSmallest();
                errorFrames++;
                std::lock_guard<std::mutex> l(lock);
                st.errors++;
                return 0;
            }
            if (o.codecType != vd2::CODEC_AVC || o.pictureCount != 1 || o.framePitch < o.frameWidth
                || o.framePitch > 4096 || o.frameHeight == 0 || o.frameHeight > MAX_HEIGHT + 32 || (o.frameHeight & 1)
                || (size_t) o.framePitch * o.frameHeight * 3 / 2 > outputs[j].size) {
                char b[160];
                snprintf(b, sizeof(b), "codec %u, %u picture(s), %ux%u pitch %u", o.codecType, o.pictureCount,
                         o.frameWidth, o.frameHeight, o.framePitch);
                disable(Reason::CopyFailed, b);
                return -1;
            }
            // the picture's own timestamp when the library gives it and it is one we sent, else the smallest waiting
            if (api.getPictureInfo != nullptr) {
                alignas(16) uint8_t info[512] = {};
                auto *pi = reinterpret_cast<vd2::AvcPictureInfo *>(info);
                pi->thisSize = sizeof(vd2::AvcPictureInfo);
                if (api.getPictureInfo(&o, info, nullptr) == 0 && pi->isValid && pi->ptsData != vd2::TIMESTAMP_INVALID) {
                    int64_t candidate = (int64_t) pi->ptsData;
                    PtsQueue copy = pts;
                    for (int64_t v = copy.popSmallest(); v != INT64_MIN; v = copy.popSmallest()) {
                        if (v == candidate) {
                            ts = candidate;
                            break;
                        }
                    }
                }
            }
            if (ts != INT64_MIN) {
                // remove exactly that one
                PtsQueue rest;
                bool removed = false;
                for (int64_t v = pts.popSmallest(); v != INT64_MIN; v = pts.popSmallest()) {
                    if (!removed && v == ts) {
                        removed = true;
                        continue;
                    }
                    rest.push(v);
                }
                pts = rest;
            } else {
                ts = pts.popSmallest();
            }
            errorFrames = 0;
            state[j] = Buf::Ready;
            ready = j;
            readyInfo = o;
            // the visible picture: the stream's cropping when it fits this picture, else the whole picture
            int w = (int) o.frameWidth;
            int h = (int) o.frameHeight;
            int left = 0, top = 0;
            if (traits.valid && traits.codedWidth >= traits.width && traits.cropLeft + traits.width <= (int) o.framePitch
                && traits.cropTop + traits.height <= (int) o.frameHeight && traits.width <= (int) o.frameWidth + 16) {
                w = traits.width;
                h = traits.height;
                left = traits.cropLeft;
                top = traits.cropTop;
            }
            readyPicture.width = (w & ~1);
            readyPicture.height = (h & ~1);
            readyPicture.pts = ts;
            readyLeft = left & ~1;
            readyTop = top & ~1;
            out = readyPicture;
            std::lock_guard<std::mutex> l(lock);
            st.pictures++;
            st.sessionPictures++;
            st.width = out.width;
            st.height = out.height;
            if (st.sessionPictures == 1) {
                // the point where hardware decoding is proven to work for this stream (the console log's answer)
                LOG_I("hwdec", "session %d: first picture %dx%d (decoded %ux%u, pitch %u) after %" PRIu64
                               " decode call(s), %.1f ms for the last one", session, out.width, out.height,
                      o.frameWidth, o.frameHeight, o.framePitch, decodeCalls, st.lastDecodeMs);
            }
            return 1;
        }

        int readyLeft = 0;
        int readyTop = 0;

        // the picture not copied (FFmpeg could not take it): its buffer is ours again
        void dropReady() {
            if (ready >= 0) {
                state[ready] = Buf::Free;
                ready = -1;
            }
        }

        // a Decode (au != nullptr) or Flush call with a free buffer offered
        int nativeStep(const uint8_t *au, size_t size, int64_t ptsValue, Picture &out) {
            dropReady();
            int fb = freeOutput();
            if (fb < 0) {
                disable(Reason::DecodeError, "no free frame buffer");
                return -1;
            }
            struct Shared {
                vd2::InputData in{};
                vd2::FrameBuffer frame{};
                vd2::OutputInfo out{};
                int32_t rc = 0;
            };
            auto s = std::make_shared<Shared>();
            if (au != nullptr) {
                Block &in = inputs[nextInput];
                nextInput = (nextInput + 1) % INPUTS;
                memcpy(in.p, au, size);
                s->in.thisSize = sizeof(s->in);
                s->in.pAuData = in.p;
                s->in.auSize = size;
                s->in.ptsData = ptsValue == INT64_MIN ? vd2::TIMESTAMP_INVALID : (uint64_t) ptsValue;
                s->in.dtsData = vd2::TIMESTAMP_INVALID;
            }
            s->frame.thisSize = sizeof(s->frame);
            s->frame.pFrameBuffer = outputs[fb].p;
            s->frame.frameBufferSize = frameSize;
            s->out.thisSize = sizeof(s->out);
            Api a = api;
            void *d = decoder;
            bool decode = au != nullptr;
            double t0 = nowSeconds();
            // the first calls of a stream are recorded step by step (where a first decode fails); later ones are not
            bool record = decodeCalls < RECORDED_CALLS;
            std::string what = std::string(decode ? "Decode" : "Flush") + " (call " + std::to_string(decodeCalls + 1)
                               + ", " + std::to_string(size) + " bytes)";
            if (!call([s, a, d, decode] {
                s->rc = decode ? a.decode(d, &s->in, &s->frame, &s->out) : a.flush(d, &s->frame, &s->out);
            }, callTimeout, what.c_str(), record)) {
                return -1;
            }
            if (record && decodeCalls + 1 == RECORDED_CALLS) {
                mark("decoding (calls after the first " + std::to_string(RECORDED_CALLS) + " are not recorded)");
            }
            double ms = (nowSeconds() - t0) * 1000;
            fresh = false;
            {
                std::lock_guard<std::mutex> l(lock);
                st.lastDecodeMs = ms;
                st.maxDecodeMs = std::max(st.maxDecodeMs, ms);
                decodeTotalMs += ms;
                decodeCalls++;
                st.avgDecodeMs = decodeTotalMs / (double) decodeCalls;
            }
            if (s->rc < 0) {
                // the buffers' ownership is unknown after a native error: never reuse them in this run
                disable(Reason::DecodeError, std::string(decode ? "Decode " : "Flush ") + hex(s->rc));
                std::lock_guard<std::mutex> l(lock);
                st.errors++;
                return -1;
            }
            if (s->frame.isAccepted) {
                state[fb] = Buf::Decoder;
            }
            int r = takeOutput(s->out, fb, out);
            if (r == 0 && errorFrames >= ERROR_FRAMES_LIMIT) {
                LOG_W("hwdec", "session %d: %d error pictures in a row from the decoder: reported to mpv as an error",
                      session, errorFrames);
                errorFrames = 0;
                return -1;   // a stream the decoder keeps failing on: mpv switches to software
            }
            return r;
        }
    };

    Broker &Broker::get() {
        static Broker *b = new Broker();   // never destroyed: a stuck decoder thread may still reach it at exit
        return *b;
    }

    Broker::Broker() : impl(new Impl()) {
        impl->st.built = false;
    }

    Broker::~Broker() = default;

    void Broker::setBuilt(bool built) {
        impl->built = built;
        std::lock_guard<std::mutex> l(impl->lock);
        impl->st.built = built;
    }

    void Broker::setEnabled(bool on) {
        impl->enabled = on;
        std::lock_guard<std::mutex> l(impl->lock);
        impl->st.enabled = on;
    }

    bool Broker::usable() const {
        return impl->built && impl->enabled && !impl->disabled && !impl->testRan;
    }

    void Broker::setExtended(bool) {}   // the validated backend's mode: this one has its own checks

    void Broker::setExtendedDepth(unsigned, int) {}
    void Broker::setExtendedFloor(unsigned) {}

    void Broker::noteTooSlow() {}

    void Broker::setMarkerPath(const std::string &path) {
        std::lock_guard<std::mutex> l(g_markLock);
        g_markPath = path;
    }

    void Broker::useApi(const Api &api) {
        impl->api = api;
        impl->testApi = true;
        impl->apiReady = false;
    }

    void Broker::setTimeouts(double callSeconds, double setupSeconds) {
        impl->callTimeout = callSeconds;
        impl->setupTimeout = setupSeconds;
    }

    int Broker::open(int profile, int level, int width, int height, const uint8_t *extradata, size_t extradataSize,
                     std::string &why) {
        Impl &d = *impl;
        std::lock_guard<std::mutex> calls(d.calls);
        auto refuse = [&d, &why](Reason r, const std::string &detail) {
            why = std::string(reasonText(r)) + (detail.empty() ? "" : " (" + detail + ")");
            std::lock_guard<std::mutex> l(d.lock);
            d.st.lastReason = r;
            return -1;
        };
        if (!d.built) {
            return refuse(Reason::NotInThisBuild, "");
        }
        if (!d.enabled) {
            return refuse(Reason::SettingOff, "");
        }
        if (d.disabled) {
            return refuse(Reason::Disabled, reasonText(d.disabledBy));
        }
        if (d.testRan) {
            return refuse(Reason::Disabled, "the decoder self-test ran in this run: restart V7 Player");
        }
        Traits t;
        if (!fromExtradata(extradata, extradataSize, t)) {
            t = Traits();
            if (profile > 0 && profile != 66 && profile != 77 && profile != 100) {
                return refuse(Reason::Profile, "profile " + std::to_string(profile));
            }
            if (width > MAX_WIDTH || height > MAX_HEIGHT) {
                return refuse(Reason::TooLarge, std::to_string(width) + "x" + std::to_string(height));
            }
            if (level > MAX_LEVEL) {
                return refuse(Reason::Level, "level " + std::to_string(level));
            }
        }
        Reason r = check(t);
        if (r != Reason::None) {
            return refuse(r, t.valid ? std::to_string(t.codedWidth) + "x" + std::to_string(t.codedHeight) + " profile "
                                       + std::to_string(t.profile) : "");
        }
        if (d.session >= 0) {
            return refuse(Reason::Busy, "");
        }
        // native work from here on: the crash guard's file first, with every step (HWDEC-1-FIX1 wrote its marker
        // only once the decoder existed, so the crash while creating it left none)
        d.prefix = "session " + std::to_string(d.sessionCounter + 1) + ": ";
        d.mark(d.created ? "open (Reset of the decoder)" : "open (load the library and create the decoder)");
        std::string detail;
        if (!d.ensureApi(r, detail)) {
            d.disable(r, detail);
            {
                std::lock_guard<std::mutex> l(d.lock);
                d.st.initError = detail;
            }
            return refuse(r, detail);
        }
        if (!d.created) {
            double t0 = nowSeconds();
            if (!d.create(r, detail)) {
                d.disable(r, detail);
                {
                    std::lock_guard<std::mutex> l(d.lock);
                    d.st.initError = detail;
                }
                return refuse(r, detail);
            }
            LOG_I("hwdec", "decoder ready in %.0f ms", (nowSeconds() - t0) * 1000);
            std::lock_guard<std::mutex> l(d.lock);
            d.st.loaded = true;
        } else if (!d.resetDecoder()) {
            return refuse(Reason::Disabled, "Reset");
        }
        d.startSession(t);
        d.mark("decoding (the first access unit next)");
        LOG_I("hwdec", "session %d: H.264 %s in hardware", d.session,
              t.valid ? (std::to_string(t.width) + "x" + std::to_string(t.height) + " profile "
                         + std::to_string(t.profile) + " level " + std::to_string(t.level)).c_str()
                      : "(parameters in the stream)");
        return d.session;
    }

    int Broker::decode(int session, const uint8_t *au, size_t size, int64_t ptsValue, Picture &out) {
        Impl &d = *impl;
        std::lock_guard<std::mutex> calls(d.calls);
        if (session != d.session || d.disabled || !d.created) {
            return -1;
        }
        if (size == 0 || au == nullptr) {
            return 0;
        }
        if (size > MAX_AU_BYTES) {
            std::lock_guard<std::mutex> l(d.lock);
            d.st.lastReason = Reason::AuTooLarge;
            d.st.errors++;
            return -1;
        }
        AuInfo info = inspect(au, size);
        if (info.sps) {
            Reason r = check(info.traits);
            if (r != Reason::None) {
                if (d.sessionFault == Reason::None) {
                    LOG_W("hwdec", "session %d: the stream changed to %dx%d profile %d (%s): software decoding", d.session,
                          info.traits.codedWidth, info.traits.codedHeight, info.traits.profile, reasonText(r));
                }
                d.sessionFault = r;
                std::lock_guard<std::mutex> l(d.lock);
                d.st.lastReason = r;
                return -1;
            }
            if (d.traits.valid && (info.traits.codedWidth != d.traits.codedWidth
                                   || info.traits.codedHeight != d.traits.codedHeight)) {
                // a new picture size (adaptive streams): a clean start at this key frame
                LOG_I("hwdec", "session %d: picture size %dx%d -> %dx%d", d.session, d.traits.width, d.traits.height,
                      info.traits.width, info.traits.height);
                if (!d.resetDecoder()) {
                    return -1;
                }
                d.pts.clear();
                d.waitingKey = true;
            }
            d.traits = info.traits;
        }
        if (d.sessionFault != Reason::None) {
            return -1;
        }
        if (d.waitingKey) {
            if (!(info.idr || (info.sps && info.slice))) {
                std::lock_guard<std::mutex> l(d.lock);
                d.st.skipped++;
                return 0;
            }
            d.waitingKey = false;
        }
        d.pts.push(ptsValue);
        return d.nativeStep(au, size, ptsValue, out);
    }

    int Broker::drain(int session, Picture &out) {
        Impl &d = *impl;
        std::lock_guard<std::mutex> calls(d.calls);
        if (session != d.session || d.disabled || !d.created) {
            return -1;
        }
        if (d.fresh) {
            return 0;
        }
        return d.nativeStep(nullptr, 0, INT64_MIN, out);
    }

    bool Broker::copy(int session, uint8_t *y, int lineY, uint8_t *u, int lineU, uint8_t *v, int lineV) {
        Impl &d = *impl;
        std::lock_guard<std::mutex> calls(d.calls);
        if (session != d.session || d.ready < 0) {
            return false;
        }
        double t0 = nowSeconds();
        const vd2::OutputInfo &o = d.readyInfo;
        bool ok = copyNv12((const uint8_t *) d.outputs[d.ready].p, d.outputs[d.ready].size, (int) o.framePitch,
                           (int) o.frameHeight, d.readyLeft, d.readyTop, d.readyPicture.width, d.readyPicture.height,
                           y, lineY, u, lineU, v, lineV);
        d.dropReady();   // copied (or not copyable): the buffer is ours again
        double ms = (nowSeconds() - t0) * 1000;
        d.copies++;
        d.copyTotalMs += ms;
        std::lock_guard<std::mutex> l(d.lock);
        d.st.copyMs = d.copyTotalMs / (double) d.copies;
        if (!ok) {
            d.st.errors++;
            d.st.lastReason = Reason::CopyFailed;
        }
        return ok;
    }

    void Broker::flush(int session) {
        Impl &d = *impl;
        std::lock_guard<std::mutex> calls(d.calls);
        if (session != d.session || d.disabled || !d.created) {
            return;
        }
        d.dropReady();
        d.resetDecoder();
        d.pts.clear();
        d.waitingKey = true;
        d.errorFrames = 0;
        d.sessionFault = Reason::None;
    }

    void Broker::close(int session) {
        Impl &d = *impl;
        std::lock_guard<std::mutex> calls(d.calls);
        if (session != d.session) {
            return;
        }
        d.dropReady();
        if (!d.disabled && d.created) {
            d.resetDecoder();   // the next stream starts clean; the decoder holds no buffer
        }
        LOG_I("hwdec", "session %d closed: %" PRIu64 " pictures, decode avg %.2f ms max %.2f ms, copy avg %.2f ms, "
                       "%" PRIu64 " errors, %" PRIu64 " skipped", d.session, d.st.sessionPictures, d.st.avgDecodeMs,
              d.st.maxDecodeMs, d.st.copyMs, d.st.errors, d.st.skipped);
        d.session = -1;
        d.sessionFault = Reason::None;
        d.pts.clear();
        if (!d.disabled) {
            d.removeMarker();   // a stopped decoder (fault) keeps the marker until the app exits cleanly
        }
        std::lock_guard<std::mutex> l(d.lock);
        d.st.active = false;
    }

    Status Broker::status() const {
        std::lock_guard<std::mutex> l(impl->lock);
        Status s = impl->st;
        if (impl->disabled && s.lastReason == Reason::None) {
            s.lastReason = impl->disabledBy;
        }
        return s;
    }

    void Broker::shutdown() {
        Impl &d = *impl;
        std::lock_guard<std::mutex> calls(d.calls);
        if (d.created && d.worker != nullptr && !d.worker->stuck() && d.decoder != nullptr) {
            d.prefix = "exit: ";
            auto rc = std::make_shared<int32_t>(0);
            void *dec = d.decoder;
            Api a = d.api;
            if (d.call([rc, a, dec] { *rc = a.deleteDecoder(dec); }, d.setupTimeout, "DeleteDecoder") && *rc == 0) {
                d.decoder = nullptr;
                pauseSeconds(0.05);   // the compute queue settles
                void *q = d.queue;
                if (q != nullptr && d.call([rc, a, q] { *rc = a.releaseComputeQueue(q); }, d.setupTimeout,
                                           "ReleaseComputeQueue") && *rc == 0) {
                    d.queue = nullptr;
                }
                LOG_I("hwdec", "decoder deleted at exit (queue %s)", d.queue == nullptr ? "released" : "kept");
            } else {
                LOG_W("hwdec", "DeleteDecoder at exit: %s", hex(*rc).c_str());
            }
            d.created = false;
        }
        // the memory goes with the process: freeing it here could race the GPU for nothing
        if (!d.disabled || d.disabledBy != Reason::Timeout) {
            d.removeMarker();
        }
    }

    std::string Broker::probe() {
        Impl &d = *impl;
        std::lock_guard<std::mutex> calls(d.calls);
        std::string out;
        Reason r = Reason::None;
        std::string detail;
        d.prefix = "probe: ";
        d.mark("load libSceVideodec2");
        if (!d.ensureApi(r, detail)) {
            d.removeMarker();
            return std::string("libSceVideodec2: ") + reasonText(r) + (detail.empty() ? "" : " (" + detail + ")") + "\n";
        }
        out += "libSceVideodec2: loaded (" + d.api.loadDetail + ")\n";
        if (d.worker != nullptr && d.worker->stuck()) {
            return out + "decoder thread stuck: no query\n";
        }
        Api a = d.api;
        struct Shared {
            vd2::ComputeMemoryInfo cm{};
            vd2::DecoderConfigInfo cfg{};
            vd2::DecoderMemoryInfo mem{};
            int32_t rc = 0;
        };
        auto s = std::make_shared<Shared>();
        s->cm.thisSize = sizeof(s->cm);
        if (d.call([s, a] { s->rc = a.queryComputeMemoryInfo(&s->cm); }, d.setupTimeout, "probe compute")) {
            out += "compute queue memory: " + hex(s->rc) + ", " + std::to_string(s->cm.cpuGpuMemorySize) + " bytes\n";
        }
        auto query = [&](const char *name, vd2::QueryDecoderMemoryInfoFn fn, uint32_t codec, int w, int h, int level,
                         int dpb) {
            if (fn == nullptr) {
                out += std::string(name) + ": no function in this system library\n";
                return;
            }
            s->cfg = vd2::DecoderConfigInfo();
            s->cfg.thisSize = sizeof(s->cfg);
            s->cfg.resourceType = vd2::RESOURCE_TYPE_COMPUTE;
            s->cfg.codecType = codec;
            s->cfg.profile = codec == vd2::CODEC_AVC ? 100 : 1;
            s->cfg.maxLevel = (uint32_t) level;
            s->cfg.maxFrameWidth = w;
            s->cfg.maxFrameHeight = h;
            s->cfg.maxDpbFrameCount = dpb;
            s->cfg.decodePipelineDepth = 1;
            s->cfg.cpuThreadPriority = -1;
            s->cfg.optimizeProgressiveVideo = true;
            s->mem = vd2::DecoderMemoryInfo();
            s->mem.thisSize = sizeof(s->mem);
            std::string label = std::string(name) + " " + std::to_string(w) + "x" + std::to_string(h)
                                + (dpb != 16 ? ", level " + std::to_string(level) + ", " + std::to_string(dpb)
                                               + " reference frames" : std::string());
            if (d.call([s, fn] { s->rc = fn(&s->cfg, &s->mem); }, d.setupTimeout, label.c_str())) {
                out += label + ": " + hex(s->rc)
                       + (s->rc == 0 ? ", needs cpu " + std::to_string(s->mem.cpuMemorySize) + " gpu "
                                       + std::to_string(s->mem.gpuMemorySize) + " shared "
                                       + std::to_string(s->mem.cpuGpuMemorySize) + " frame "
                                       + std::to_string(s->mem.maxFrameBufferSize) : std::string()) + "\n";
            }
        };
        query("H.264", a.queryDecoderMemoryInfo, vd2::CODEC_AVC, 1920, 1088, 51, 16);
        query("H.264 4K", a.queryDecoderMemoryInfo, vd2::CODEC_AVC, 3840, 2160, 52, 16);
        // HEVC: codec value from shadPS4's reading of the library (974921); a query creates nothing
        query("HEVC", a.queryHevcDecoderMemoryInfo, 974921u, 1920, 1088, 120, 16);
        query("HEVC 4K", a.queryHevcDecoderMemoryInfo, 974921u, 3840, 2160, 153, 16);
        // the reference frames' share of the memory (HWDEC-1-DIAG1): a 1080p stream at level 4.x needs at most 4
        query("H.264", a.queryDecoderMemoryInfo, vd2::CODEC_AVC, 1920, 1088, 41, 4);
        query("H.264", a.queryDecoderMemoryInfo, vd2::CODEC_AVC, 1920, 1088, 41, 8);
        query("H.264", a.queryDecoderMemoryInfo, vd2::CODEC_AVC, 1920, 1088, 51, 4);
        if (!d.disabled) {
            d.removeMarker();
        }
        return out;
    }

    // ------------------------------------------------------------------ the self-test (HWDEC-1-DIAG1)
    bool Broker::testBegin(const Shape &shape, int frame, std::string &why) {
        Impl &d = *impl;
        std::lock_guard<std::mutex> calls(d.calls);
        const int frames = (int) (sizeof(testframes::FRAMES) / sizeof(testframes::FRAMES[0]));
        if (!d.built) {
            why = reasonText(Reason::NotInThisBuild);
            return false;
        }
        if (d.created || d.testRan || d.session >= 0 || d.disabled || frame < 0 || frame >= frames) {
            why = "hardware decoder work already happened in this run: restart V7 Player, then run the test first";
            return false;
        }
        d.shape = shape;
        d.testFrame = frame;
        d.testRan = true;
        d.testActive = true;
        d.testNext = 1;
        d.testSession = -1;
        d.testHavePicture = false;
        d.prefix = std::string("self-test ") + shape.name + ": ";
        LOG_I("hwdec", "self-test: %s (up to %dx%d, profile %d, level %d, %d reference frames, pictures in %s memory), "
                       "test picture %s; hardware playback is off for the rest of this run", shape.name, shape.width,
              shape.height, shape.profile, shape.level, shape.dpbFrames, shape.garlicPictures ? "garlic" : "onion",
              testframes::FRAMES[frame].name);
        return true;
    }

    TestStep Broker::testStep(TestPicture &picture) {
        Impl &d = *impl;
        TestStep r;
        std::unique_lock<std::mutex> calls(d.calls);
        r.stage = d.testNext;
        if (!d.testActive) {
            r.finished = true;
            r.text = "no self-test is running";
            return r;
        }
        const testframes::Frame &f = testframes::FRAMES[d.testFrame];
        Reason why = Reason::None;
        std::string detail;
        auto mib = [](size_t bytes) { return diag::format("%.1f MiB", (double) bytes / 1048576.0); };
        auto addr = [](const void *p) { return diag::format("%p", p); };
        auto finish = [&](bool ok, const std::string &text) {
            r.ok = ok;
            r.finished = true;
            r.text = text;
            d.testActive = false;
            if (!d.disabled) {
                d.removeMarker();
            }
            LOG_I("hwdec", "self-test stage %d %s: %s", r.stage, ok ? "passed (last)" : "FAILED", text.c_str());
            return r;
        };
        auto pass = [&](int next, const std::string &text) {
            r.ok = true;
            r.text = text;
            d.testNext = next;
            LOG_I("hwdec", "self-test stage %d passed: %s", r.stage, text.c_str());
            return r;
        };
        auto failure = [&](const char *what) {
            return std::string(what) + ": " + reasonText(why) + (detail.empty() ? "" : " (" + detail + ")");
        };
        switch (d.testNext) {
            case 1: {   // load the library
                d.mark("stage 1: load libSceVideodec2");
                if (d.apiReady) {
                    return pass(2, "already loaded in this run (" + d.api.loadDetail + ")");
                }
                if (d.testApi) {
                    return pass(2, "simulated library (host test)");
                }
                if (!loadModule(d.moduleHandle, why, detail)) {
                    return finish(false, failure("the library did not load"));
                }
                return pass(2, "module handle " + hex(d.moduleHandle) + (detail.empty() ? "" : ", " + detail));
            }
            case 2: {   // resolve and check its functions
                d.mark("stage 2: resolve the functions");
                std::string report;
                if (!d.apiReady) {
                    if (!d.testApi && !resolveSymbols(d.moduleHandle, d.api, why, detail, report)) {
                        return finish(false, failure("functions missing") + (report.empty() ? "" : "\n" + report));
                    }
                    d.apiReady = true;
                }
                return pass(3, report.empty() ? "functions resolved (" + d.api.loadDetail + ")" : report);
            }
            case 3: {   // the needs, without allocating anything
                d.mark("stage 3: query the memory needs");
                if (!d.queryNeeds(why, detail)) {
                    return finish(false, failure("memory query"));
                }
                const auto &m = d.setup->mem;
                size_t total = d.setup->cm.cpuGpuMemorySize + m.cpuMemorySize + m.gpuMemorySize + m.cpuGpuMemorySize
                               + (size_t) INPUTS * MAX_AU_BYTES + (size_t) OUTPUTS * m.maxFrameBufferSize;
                AuInfo au = inspect(f.data, f.size);
                return pass(4, "compute queue " + std::to_string(d.setup->cm.cpuGpuMemorySize) + ", decoder cpu "
                               + std::to_string(m.cpuMemorySize) + ", gpu " + std::to_string(m.gpuMemorySize)
                               + ", shared " + std::to_string(m.cpuGpuMemorySize) + ", " + std::to_string(OUTPUTS)
                               + " pictures of " + std::to_string(m.maxFrameBufferSize) + " (align "
                               + std::to_string(m.frameBufferAlignment) + "), 2 inputs of " + mib(MAX_AU_BYTES)
                               + "\ntotal to allocate " + mib(total) + "; the test picture's stream needs up to "
                               + std::to_string(levelDpbFrames(au.traits.level, au.traits.codedWidth,
                                                               au.traits.codedHeight))
                               + " reference frames (level " + std::to_string(au.traits.level) + "), the decoder is set "
                               + "for " + std::to_string(d.shape.dpbFrames));
            }
            case 4: {   // every block
                d.mark("stage 4: allocate and map the memory");
                if (!d.allocateAll(why, detail)) {
                    return finish(false, failure("memory"));
                }
                size_t total = d.compute.size + d.cpu.size + d.gpu.size + d.cpuGpu.size;
                for (const auto &b: d.inputs) {
                    total += b.size;
                }
                for (const auto &b: d.outputs) {
                    total += b.size;
                }
                return pass(5, "compute " + addr(d.compute.p) + " " + mib(d.compute.size) + " onion, cpu " + addr(d.cpu.p)
                               + " " + mib(d.cpu.size) + " onion, gpu " + addr(d.gpu.p) + " " + mib(d.gpu.size)
                               + " garlic, shared " + addr(d.cpuGpu.p) + " " + mib(d.cpuGpu.size) + " onion\n"
                               + std::to_string(INPUTS) + " inputs " + mib(MAX_AU_BYTES) + " onion, "
                               + std::to_string(OUTPUTS) + " pictures " + mib(d.frameSize) + " "
                               + (d.shape.garlicPictures ? "garlic" : "onion") + "; total " + mib(total));
            }
            case 5: {   // the compute queue
                d.mark("stage 5: create the compute queue");
                if (!d.makeQueue(why, detail)) {
                    return finish(false, failure("compute queue"));
                }
                return pass(6, "compute queue " + addr(d.queue));
            }
            case 6: {   // the decoder
                d.mark("stage 6: create the decoder");
                if (!d.makeDecoder(why, detail)) {
                    return finish(false, failure("decoder"));
                }
                const auto &a = d.setup->again;
                const auto &m = d.setup->mem;
                bool same = a.cpuMemorySize == m.cpuMemorySize && a.gpuMemorySize == m.gpuMemorySize
                            && a.cpuGpuMemorySize == m.cpuGpuMemorySize && a.maxFrameBufferSize == m.maxFrameBufferSize;
                {
                    std::lock_guard<std::mutex> l(d.lock);
                    d.st.loaded = true;
                }
                return pass(7, "decoder " + addr(d.decoder) + "; needs with the queue "
                               + (same ? std::string("as queried") : "cpu " + std::to_string(a.cpuMemorySize) + " gpu "
                                                                     + std::to_string(a.gpuMemorySize)));
            }
            case 7: {   // one access unit (SPS, PPS, IDR)
                d.mark("stage 7: decode the test picture");
                AuInfo au = inspect(f.data, f.size);
                d.startSession(au.traits);
                d.testSession = d.session;
                calls.unlock();   // decode() takes the bridge lock itself (nothing else uses the decoder: testRan)
                Picture pic;
                double t0 = nowSeconds();
                int rc = decode(d.testSession, f.data, f.size, 1000, pic);
                double ms = (nowSeconds() - t0) * 1000;
                calls.lock();
                if (rc < 0) {
                    return finish(false, "Decode failed: " + std::string(reasonText(status().lastReason)));
                }
                d.testHavePicture = rc == 1;
                d.testPicture = pic;
                return pass(8, diag::format("Decode returned in %.1f ms: %s", ms, rc == 1 ? "a picture at once"
                                                                                         : "no picture yet (held)"));
            }
            case 8: {   // the picture (Flush when Decode gave none)
                d.mark("stage 8: take the decoded picture");
                int flushes = 0;
                if (!d.testHavePicture) {
                    calls.unlock();
                    Picture pic;
                    int rc = 0;
                    while (flushes < OUTPUTS && (rc = drain(d.testSession, pic)) == 0) {
                        flushes++;
                    }
                    calls.lock();
                    if (rc != 1) {
                        return finish(false, rc < 0 ? "Flush failed: " + std::string(reasonText(status().lastReason))
                                                    : "no picture after " + std::to_string(flushes) + " Flush calls");
                    }
                    d.testHavePicture = true;
                    d.testPicture = pic;
                    flushes++;
                }
                const vd2::OutputInfo &o = d.readyInfo;
                return pass(9, diag::format("picture %dx%d (decoded %ux%u, pitch %u, buffer %p, %s)%s",
                                            d.testPicture.width, d.testPicture.height, o.frameWidth, o.frameHeight,
                                            o.framePitch, o.pFrameBuffer, o.isErrorFrame ? "ERROR FRAME" : "valid",
                                            flushes ? diag::format(" after %d Flush call(s)", flushes).c_str() : ""));
            }
            case 9: {   // copy it, compare with FFmpeg's picture
                d.mark("stage 9: copy the picture");
                int w = d.testPicture.width;
                int h = d.testPicture.height;
                picture = TestPicture();
                picture.width = w;
                picture.height = h;
                picture.y.assign((size_t) w * (size_t) h, 0);
                picture.u.assign((size_t) (w / 2) * (size_t) (h / 2), 0);
                picture.v.assign(picture.u.size(), 0);
                calls.unlock();
                double t0 = nowSeconds();
                bool ok = copy(d.testSession, picture.y.data(), w, picture.u.data(), w / 2, picture.v.data(), w / 2);
                double ms = (nowSeconds() - t0) * 1000;
                close(d.testSession);
                calls.lock();
                d.testSession = -1;
                if (!ok) {
                    return finish(false, "the picture could not be copied (" + std::string(reasonText(status().lastReason))
                                         + ")");
                }
                uint64_t hash = fnv1a(picture.y.data(), picture.y.size());
                hash = fnv1a(picture.u.data(), picture.u.size(), hash);
                hash = fnv1a(picture.v.data(), picture.v.size(), hash);
                picture.hash = hash;
                picture.matches = hash == f.pictureHash && w == f.width && h == f.height;
                return pass(11, diag::format("copied in %.1f ms; picture hash %016llx: %s", ms, (unsigned long long) hash,
                                             picture.matches ? "identical to FFmpeg's decoding"
                                                             : diag::format("DIFFERS from FFmpeg's %016llx",
                                                                            (unsigned long long) f.pictureHash).c_str()));
            }
            case 11: {   // the free direct memory query added in HWDEC-1-FIX1, alone and last
                d.mark("stage 11: free direct memory query (sceKernelAvailableDirectMemorySize)");
                if (d.api.memoryInfo == nullptr) {
                    return finish(true, "not available in this build");
                }
                size_t largest = 0, total = 0;
                d.api.memoryInfo(&largest, &total);
                return finish(true, "largest free block " + mib(largest) + " of " + mib(total) + " (after the test's "
                                    + "allocations)");
            }
            default:
                return finish(false, "unknown stage");
        }
    }

    void Broker::resetForTests() {
        {
            std::lock_guard<std::mutex> l(g_markLock);
            g_markPath.clear();
            g_markPrefix.clear();
        }
        Impl *old = impl.release();
        // a worker still inside a call is leaked on purpose (its thread may still write); otherwise destroyed
        if (old->worker != nullptr && (!old->worker->stuck() || old->worker->idle())) {
            delete old->worker;
        }
        old->worker = nullptr;
        delete old;
        impl.reset(new Impl());
    }

    // ------------------------------------------------------------------ the console's library
#ifdef __PS4__
    namespace {
        struct DirectBlock {
            void *p;
            size_t size;
            off_t offset;
        };

        std::mutex directLock;
        std::vector<DirectBlock> directBlocks;

        void *directAllocate(size_t size, size_t align, bool garlic, int32_t *code) {
            size = (size + align - 1) / align * align;
            off_t offset = 0;
            // memory types: 0 = WB_ONION (CPU-coherent), 3 = WC_GARLIC (GPU); 0x33 = CPU read/write + GPU read/write
            markStep("sceKernelAllocateDirectMemory " + std::to_string(size) + " bytes, type " + (garlic ? "3" : "0")
                     + ", align " + std::to_string(align));
            int32_t rc = sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), size, align, garlic ? 3 : 0,
                                                       &offset);
            if (rc != 0) {
                *code = rc;
                return nullptr;
            }
            void *p = nullptr;
            markStep("sceKernelMapDirectMemory offset " + std::to_string((long long) offset) + ", protection 0x33");
            rc = sceKernelMapDirectMemory(&p, size, 0x33, 0, offset, align);
            if (rc != 0 || p == nullptr) {
                sceKernelReleaseDirectMemory(offset, size);
                *code = rc;
                return nullptr;
            }
            if (!garlic) {
                markStep("clear the mapped memory");
                memset(p, 0, size);
            }
            std::lock_guard<std::mutex> l(directLock);
            directBlocks.push_back({p, size, offset});
            return p;
        }

        // for the log. This OpenOrbis header declares sceKernelAvailableDirectMemorySize's two results as values;
        // the library writes them through pointers (searchStart, searchEnd, alignment, *physAddrOut, *sizeOut).
        void directMemoryInfo(size_t *largestFree, size_t *total) {
            using Fn = int32_t (*)(off_t, off_t, size_t, off_t *, size_t *);
            auto fn = reinterpret_cast<Fn>(reinterpret_cast<void *>(&sceKernelAvailableDirectMemorySize));
            off_t start = 0;
            size_t size = 0;
            *total = sceKernelGetDirectMemorySize();
            *largestFree = fn(0, (off_t) *total, 0x4000, &start, &size) == 0 ? size : 0;
        }

        void directRelease(void *p, size_t) {
            std::lock_guard<std::mutex> l(directLock);
            for (size_t i = 0; i < directBlocks.size(); i++) {
                if (directBlocks[i].p == p) {
                    sceKernelMunmap(p, directBlocks[i].size);
                    sceKernelReleaseDirectMemory(directBlocks[i].offset, directBlocks[i].size);
                    directBlocks.erase(directBlocks.begin() + (long) i);
                    return;
                }
            }
        }

        int moduleHandle(const char *name) {
            OrbisKernelModule handles[256];
            size_t count = 0;
            if (sceKernelGetModuleList(handles, 256, &count) != 0) {
                return -1;
            }
            for (size_t i = 0; i < count && i < 256; i++) {
                OrbisKernelModuleInfo info;
                memset(&info, 0, sizeof(info));
                info.size = sizeof(info);
                if (sceKernelGetModuleInfo(handles[i], &info) != 0) {
                    continue;
                }
                info.name[sizeof(info.name) - 1] = '\0';
                if (strstr(info.name, name) != nullptr) {
                    return (int) handles[i];
                }
            }
            return -1;
        }
    }

    namespace {
        int32_t g_loadRc = 0;
    }

    bool loadModule(int &handle, Reason &why, std::string &detail) {
        g_loadRc = 0;
        // HWDEC-1-FIX2: the decoder core first. With only 0xCF loaded, DIAG1 crashed inside AllocateComputeQueue on
        // 13.02 (queries worked: they need no core). stremio-ps4 (tested on 13.02) registers VdecCore through
        // Sysmodule ("needed on newer firmware"); ps4-cast loads Vdecwrap (0xD0) with Videodec2. Both are done here,
        // before the library, every time (loading a loaded module is harmless); their results go to the log.
        markStep("sceSysmoduleLoadModuleInternal(VdecCore 0x80000015)");
        int32_t core = (int32_t) sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_VDECCORE);
        markStep("sceSysmoduleLoadModule(Vdecwrap 0xD0)");
        int32_t wrap = sceSysmoduleLoadModule(ORBIS_SYSMODULE_VDECWRAP);
        LOG_I("hwdec", "decoder core modules: VdecCore %s, Vdecwrap %s", hex(core).c_str(), hex(wrap).c_str());
        handle = moduleHandle("libSceVideodec2");
        bool already = handle >= 0;
        if (!already) {
            markStep("sceSysmoduleLoadModule(0xCF)");
            g_loadRc = sceSysmoduleLoadModule(ORBIS_SYSMODULE_VIDEODEC2);   // public module id 0x00CF
            markStep("find the loaded module");
            handle = moduleHandle("libSceVideodec2");
        }
        if (handle < 0) {
            why = Reason::ModuleUnavailable;
            detail = "sceSysmoduleLoadModule " + hex(g_loadRc);
            return false;
        }
        detail = (already ? std::string("already loaded") : "sceSysmoduleLoadModule " + hex(g_loadRc)) + "; VdecCore "
                 + hex(core) + ", Vdecwrap " + hex(wrap);
        return true;
    }

    bool resolveSymbols(int handle, Api &a, Reason &why, std::string &detail, std::string &report) {
        // every function must lie in one of the module's executable segments
        OrbisKernelModuleInfo info;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        bool haveInfo = sceKernelGetModuleInfo(handle, &info) == 0;
        int found = 0;
        int inside = 0;
        std::string missing;
        auto sym = [&](const char *name, auto &fn, bool required) {
            markStep(std::string("sceKernelDlsym ") + name);
            void *addr = nullptr;
            if (sceKernelDlsym(handle, name, &addr) != 0 || addr == nullptr) {
                if (required) {
                    missing += (missing.empty() ? "" : ", ") + std::string(name);
                }
                return false;
            }
            found++;
            for (uint32_t i = 0; haveInfo && i < info.segmentCount && i < 4; i++) {
                auto *base = (const uint8_t *) info.segmentInfo[i].address;
                auto *at = (const uint8_t *) addr;
                if (at >= base && at < base + info.segmentInfo[i].size && (info.segmentInfo[i].prot & 0x4) != 0) {
                    inside++;
                    break;
                }
            }
            fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(addr);
            return true;
        };
        // all of them looked up (a missing one does not hide the others)
        bool ok = sym("sceVideodec2QueryComputeMemoryInfo", a.queryComputeMemoryInfo, true);
        ok = sym("sceVideodec2AllocateComputeQueue", a.allocateComputeQueue, true) && ok;
        ok = sym("sceVideodec2ReleaseComputeQueue", a.releaseComputeQueue, true) && ok;
        ok = sym("sceVideodec2QueryDecoderMemoryInfo", a.queryDecoderMemoryInfo, true) && ok;
        ok = sym("sceVideodec2CreateDecoder", a.createDecoder, true) && ok;
        ok = sym("sceVideodec2DeleteDecoder", a.deleteDecoder, true) && ok;
        ok = sym("sceVideodec2Decode", a.decode, true) && ok;
        ok = sym("sceVideodec2Flush", a.flush, true) && ok;
        ok = sym("sceVideodec2Reset", a.reset, true) && ok;
        bool picture = sym("sceVideodec2GetPictureInfo", a.getPictureInfo, false);
        bool hevc = sym("sceVideodec2QueryHevcDecoderMemoryInfo", a.queryHevcDecoderMemoryInfo, false);
        report = std::to_string(found) + " functions found, " + std::to_string(inside) + " of them in the library's "
                 + "executable segments" + (haveInfo ? " (" + std::to_string(info.segmentCount) + " segments)"
                                                     : " (no module information)")
                 + (picture ? "; GetPictureInfo present" : "; no GetPictureInfo")
                 + (hevc ? "; HEVC query present" : "; no HEVC query");
        if (!ok) {
            why = Reason::SymbolsMissing;
            detail = "missing: " + missing;
            return false;
        }
        a.allocate = directAllocate;
        a.release = directRelease;
        a.memoryInfo = directMemoryInfo;
        a.loadDetail = std::string("module ") + hex(handle) + (g_loadRc != 0 ? ", load " + hex(g_loadRc) : "")
                       + (picture ? ", picture info" : ", no picture info") + (hevc ? ", HEVC query" : ", no HEVC query");
        return true;
    }

    bool loadNative(Api &a, Reason &why, std::string &detail) {
        int handle = -1;
        std::string report;
        return loadModule(handle, why, detail) && resolveSymbols(handle, a, why, detail, report);
    }
#else
    bool loadNative(Api &, Reason &why, std::string &detail) {
        why = Reason::NotInThisBuild;
        detail = "not a PS4 build";
        return false;
    }

    bool loadModule(int &handle, Reason &why, std::string &detail) {
        handle = -1;
        why = Reason::NotInThisBuild;
        detail = "not a PS4 build";
        return false;
    }

    bool resolveSymbols(int, Api &, Reason &why, std::string &detail, std::string &) {
        why = Reason::NotInThisBuild;
        detail = "not a PS4 build";
        return false;
    }
#endif
}
