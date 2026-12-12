#include "task_pool.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <new>

#include "../../platform/termination.h"
#include "../../platform/thread_tuning.h"

namespace enhance {

    namespace {
        constexpr size_t STACK_BYTES = 512 * 1024;
        std::atomic<int> sharedThreads{5};   // plus the thread that filters; the rest is for decoding, mpv and drawing
    }

    void TaskPool::setSharedThreads(int threads) {
        sharedThreads = std::max(1, std::min(7, threads));
    }

    TaskPool &TaskPool::shared() {
        static TaskPool *p = new TaskPool(sharedThreads);   // never destroyed: no joins while the app closes
        return *p;
    }

    TaskPool::TaskPool(int threads) {
        exitflow::step(exitflow::Step::PoolCreate);
        threads::prepare();
        pool.reserve(threads);
        for (int i = 0; i < threads; i++) {
            pthread_attr_t attr;
            pthread_t thread;
            if (pthread_attr_init(&attr) != 0) {
                return;
            }
            pthread_attr_setstacksize(&attr, STACK_BYTES);   // the PS4's default is small
            const int rc = pthread_create(&thread, &attr, &TaskPool::enter, this);
            pthread_attr_destroy(&attr);
            if (rc != 0) {
                return;   // fewer threads: slower, never wrong
            }
            pool.push_back(thread);
        }
        exitflow::step(exitflow::Step::PoolReady);
    }

    TaskPool::~TaskPool() {
        {
            std::lock_guard<std::mutex> l(mutex);
            stopping = true;
        }
        wake.notify_all();
        for (pthread_t t: pool) {
            pthread_join(t, nullptr);
        }
    }

    void *TaskPool::enter(void *self) {
        exitflow::step(exitflow::Step::WorkerStart);
        threads::background(threads::WORKER);
        static_cast<TaskPool *>(self)->loop();
        return nullptr;
    }

    void TaskPool::loop() {
        std::unique_lock<std::mutex> l(mutex);
        for (;;) {
            wake.wait(l, [this] { return stopping || !jobs.empty(); });
            if (stopping) {
                return;
            }
            std::function<void()> job = std::move(jobs.begin()->second);
            jobs.erase(jobs.begin());
            l.unlock();
            job();
            job = nullptr;   // what it holds is released here, without the lock
            l.lock();
        }
    }

    void TaskPool::post(uint64_t order, std::function<void()> job) {
        if (pool.empty()) {
            job();
            return;
        }
        try {
            std::lock_guard<std::mutex> l(mutex);
            jobs.try_emplace(std::make_pair(order, number++), std::move(job));
        } catch (const std::bad_alloc &) {
            // Allocation of a map node failed before ownership transferred.
            job();
            return;
        }
        wake.notify_one();
    }

    void TaskPool::parallel(int n, const std::function<void(int)> &f) {
        if (n <= 0) {
            return;
        }
        if (n == 1 || pool.empty()) {
            for (int i = 0; i < n; i++) {
                f(i);
            }
            return;
        }
        // Helpers may start after everything is done (and this function returned): they only touch what they share.
        struct Batch {
            std::atomic<int> next{0};
            int total = 0, done = 0;
            const std::function<void(int)> *f = nullptr;   // only used for parts that are not done yet
            std::mutex mutex;
            std::condition_variable finished;

            void work() {
                for (;;) {
                    const int i = next.fetch_add(1);
                    if (i >= total) {
                        return;
                    }
                    (*f)(i);
                    std::lock_guard<std::mutex> l(mutex);
                    if (++done == total) {
                        finished.notify_all();
                    }
                }
            }
        };
        std::shared_ptr<Batch> batch;
        try {
            batch = std::make_shared<Batch>();
        } catch (const std::bad_alloc &) {
            for (int i = 0; i < n; ++i) f(i);
            return;
        }
        batch->total = n;
        batch->f = &f;
        for (int i = 0; i < std::min(n - 1, threads()); i++) {
            try {
                post(0, [batch] { batch->work(); });
            } catch (const std::bad_alloc &) {
                // Function wrapper allocation. Already posted helpers still
                // have to finish before the caller's function can go away.
                break;
            }
        }
        batch->work();
        std::unique_lock<std::mutex> l(batch->mutex);
        batch->finished.wait(l, [&batch] { return batch->done == batch->total; });
    }
}
