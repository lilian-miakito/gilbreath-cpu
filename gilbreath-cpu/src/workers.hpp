#pragma once

#include "sieve.hpp"
#include <condition_variable>
#include <deque>
#include <exception>
#include <functional>
#include <future>
#include <mutex>
#include <thread>
#include <type_traits>
#include <utility>
#ifdef __linux__
#include <pthread.h>
#include <sched.h>
#endif

namespace gb {
class WorkerPool {
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<std::function<void()>> jobs;
    bool closing = false;
    std::vector<std::thread> threads;

    void work()
    {
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock lock(mutex);
                ready.wait(lock, [&] { return closing || !jobs.empty(); });
                if (jobs.empty()) return;
                job = std::move(jobs.front());
                jobs.pop_front();
            }
            job();
        }
    }

    void stop()
    {
        {
            std::lock_guard lock(mutex);
            closing = true;
        }
        ready.notify_all();
        for (auto &thread : threads) thread.join();
    }

public:
    explicit WorkerPool(unsigned workers)
    {
#ifdef __linux__
        std::vector<unsigned> cpus;
        {
            cpu_set_t allowed;
            if (sched_getaffinity(0, sizeof(allowed), &allowed) != 0)
                throw std::runtime_error("Cannot read CPU affinity.");
            for (unsigned cpu = 0; cpu < CPU_SETSIZE; ++cpu)
                if (CPU_ISSET(cpu, &allowed)) cpus.push_back(cpu);
            if (cpus.size() < workers) throw std::runtime_error("WORKERS exceeds the number of CPUs available to this process.");
        }
#endif
        threads.reserve(workers);
        try {
            for (unsigned i = 0; i < workers; ++i) {
                threads.emplace_back([this] { work(); });
#ifdef __linux__
                {
                    cpu_set_t mask;
                    CPU_ZERO(&mask);
                    CPU_SET(cpus[i], &mask);
                    if (pthread_setaffinity_np(threads.back().native_handle(), sizeof(mask), &mask) != 0)
                        throw std::runtime_error("Cannot pin a worker to its CPU.");
                }
#endif
            }
        } catch (...) {
            stop();
            throw;
        }
    }

    ~WorkerPool() { stop(); }

    template<class Process>
    auto submit(Process process)
    {
        auto task = std::make_shared<std::packaged_task<std::invoke_result_t<Process>()>>(std::move(process));
        auto result = task->get_future();
        {
            std::lock_guard lock(mutex);
            jobs.emplace_back([task] { (*task)(); });
        }
        ready.notify_one();
        return result;
    }
};

template<class Process>
Result parallel(WorkerPool &pool, unsigned count, Process process)
{
    std::vector<std::future<Result>> work;
    work.reserve(count);
    std::exception_ptr failure;
    try {
        for (unsigned i = 0; i < count; ++i)
            work.push_back(pool.submit([&process, i] { return process(i); }));
    } catch (...) {
        failure = std::current_exception();
    }
    Result result;
    for (auto &job : work) {
        try {
            result.add(job.get());
        } catch (...) {
            if (!failure) failure = std::current_exception();
        }
    }
    if (failure) std::rethrow_exception(failure);
    return result;
}

} // namespace gb
