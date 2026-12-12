// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A fixed-size pool of worker threads for background jobs, such as file analysis.
/// Do not submit jobs from the audio thread: submit locks a mutex and allocates.

#include <deckcast/base/types.hpp>

#include <condition_variable>
#include <cstddef>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <queue>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace dc {

/// Runs jobs on a fixed number of worker threads, in the order they arrive.
class ThreadPool {
public:
    /// Starts the pool. A thread count of 0 uses the number of hardware threads.
    explicit ThreadPool(usize thread_count = 0);

    /// Finishes the queued jobs, then stops the workers.
    ~ThreadPool();

    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    /// Gives the number of worker threads.
    [[nodiscard]] usize thread_count() const noexcept { return workers_.size(); }

    /// Adds a job to the queue. The future gives the job's return value or its exception.
    template <class F>
    auto submit(F job) -> std::future<std::invoke_result_t<F>> {
        using R = std::invoke_result_t<F>;
        auto task = std::make_shared<std::packaged_task<R()>>(std::move(job));
        std::future<R> future = task->get_future();
        enqueue([task] { (*task)(); });
        return future;
    }

    /// Waits until the queue is empty and no worker runs a job.
    void wait_idle();

private:
    /// Puts one wrapped job in the queue and wakes one worker.
    void enqueue(std::function<void()> job);

    /// The loop that each worker thread runs.
    void run_worker();

    std::vector<std::thread> workers_;
    std::queue<std::function<void()>> jobs_;
    std::mutex mutex_;
    std::condition_variable job_ready_;
    std::condition_variable idle_;
    usize busy_{0};
    bool stopping_{false};
};

}  // namespace dc
