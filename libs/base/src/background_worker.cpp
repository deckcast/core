// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/background_worker.hpp>

#include <utility>

namespace dc {

/// Stops a job that still runs, so that the program does not wait for its end.
BackgroundWorker::~BackgroundWorker() {
    stop_worker();
}

/// Joins the worker thread.
void BackgroundWorker::wait_for_worker() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

/// Waits for the previous job, clears the cancel flag and the resume of an earlier job, and starts the job.
void BackgroundWorker::run_worker(std::function<void()> job) {
    wait_for_worker();
    {
        const std::lock_guard lock(gate_mutex_);
        cancel_ = false;
        resumed_ = false;
    }
    worker_ = std::thread(std::move(job));
}

/// Stops the job, then joins the worker thread.
void BackgroundWorker::stop_worker() {
    cancel_job();
    wait_for_worker();
}

/// Sets the cancel flag under the lock of the gate, then wakes the waiting job.
void BackgroundWorker::cancel_job() {
    {
        const std::lock_guard lock(gate_mutex_);
        cancel_ = true;
    }
    gate_.notify_all();
}

/// Waits for a resume or a cancel, then uses the resume.
bool BackgroundWorker::wait_for_user() {
    std::unique_lock lock(gate_mutex_);
    gate_.wait(lock, [this] { return resumed_ || cancel_.load(); });
    if (cancel_) {
        return false;
    }
    resumed_ = false;
    return true;
}

/// Keeps the resume under the lock, then wakes the waiting job.
void BackgroundWorker::resume_job() {
    {
        const std::lock_guard lock(gate_mutex_);
        resumed_ = true;
    }
    gate_.notify_all();
}

}  // namespace dc
