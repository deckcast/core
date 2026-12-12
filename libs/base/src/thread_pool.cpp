// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/thread_pool.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>

namespace dc {

/// Starts the pool. A thread count of 0 uses the number of hardware threads.
ThreadPool::ThreadPool(usize thread_count) {
    if (thread_count == 0) {
        thread_count = std::max(1U, std::thread::hardware_concurrency());
    }
    workers_.reserve(thread_count);
    for (usize i = 0; i < thread_count; ++i) {
        workers_.emplace_back([this] { run_worker(); });
    }
}

/// Finishes the queued jobs, then stops the workers.
ThreadPool::~ThreadPool() {
    {
        const std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    job_ready_.notify_all();
    for (std::thread& worker : workers_) {
        worker.join();
    }
}

/// Waits until the queue is empty and no worker runs a job.
void ThreadPool::wait_idle() {
    std::unique_lock lock(mutex_);
    idle_.wait(lock, [this] { return jobs_.empty() && busy_ == 0; });
}

/// Puts one wrapped job in the queue and wakes one worker.
void ThreadPool::enqueue(std::function<void()> job) {
    {
        const std::lock_guard lock(mutex_);
        jobs_.push(std::move(job));
    }
    job_ready_.notify_one();
}

/// The loop that each worker thread runs.
void ThreadPool::run_worker() {
    for (;;) {
        std::function<void()> job;
        {
            std::unique_lock lock(mutex_);
            job_ready_.wait(lock, [this] { return stopping_ || !jobs_.empty(); });
            if (jobs_.empty()) {
                return;  // stopping_ is true and no work is left.
            }
            job = std::move(jobs_.front());
            jobs_.pop();
            ++busy_;
        }
        job();  // packaged_task keeps any exception for the future.
        {
            const std::lock_guard lock(mutex_);
            --busy_;
            if (jobs_.empty() && busy_ == 0) {
                idle_.notify_all();
            }
        }
    }
}

}  // namespace dc
