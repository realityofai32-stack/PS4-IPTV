// The threads of the video processing.
//
//   post()       a job for any thread; the lowest order first (the oldest picture), equal ones in the order they came
//   parallel()   f(0) .. f(n - 1) on idle threads and the calling one; returns when all are done. Its parts come
//                before every job. Busy threads are not waited for: the calling thread does what nobody takes, so this
//                may be called from a job.
//
// Jobs never throw (they catch what they allocate). The pool must outlive everything that posts to it: the
// destructor waits for running jobs and drops those that never started.

#ifndef PS4IPTV_PLAYER_ENHANCE_TASK_POOL_H
#define PS4IPTV_PLAYER_ENHANCE_TASK_POOL_H

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <pthread.h>
#include <utility>
#include <vector>

namespace enhance {

    class TaskPool {
    public:
        // fewer threads when the system has no more; none at all: jobs run on the calling thread, in post()
        explicit TaskPool(int threads);

        ~TaskPool();

        TaskPool(const TaskPool &) = delete;

        TaskPool &operator=(const TaskPool &) = delete;

        // The app's pool: made when it is first needed, kept until the app ends (its threads wait for work).
        static TaskPool &shared();

        // before the first shared(): how many threads it gets
        static void setSharedThreads(int threads);

        int threads() const { return (int) pool.size(); }

        void post(uint64_t order, std::function<void()> job);

        void parallel(int n, const std::function<void(int)> &f);

    private:
        std::vector<pthread_t> pool;
        std::mutex mutex;
        std::condition_variable wake;
        std::map<std::pair<uint64_t, uint64_t>, std::function<void()>> jobs;   // (order, number): the first is next
        uint64_t number = 0;
        bool stopping = false;

        static void *enter(void *self);

        void loop();
    };
}

#endif // PS4IPTV_PLAYER_ENHANCE_TASK_POOL_H
