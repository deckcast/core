// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A mixin that gives an object one worker thread. It has no window code.

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

namespace dc {

/// A mixin that gives an object, such as a page of a window, one worker thread and a cancel flag. The object must call
/// stop_worker() in its destructor, before its own members are destroyed, because the job can use them.
class BackgroundWorker {
public:
    BackgroundWorker(const BackgroundWorker&) = delete;
    BackgroundWorker& operator=(const BackgroundWorker&) = delete;
    BackgroundWorker(BackgroundWorker&&) = delete;
    BackgroundWorker& operator=(BackgroundWorker&&) = delete;

    /// Waits until the worker thread stops. The tests use it.
    void wait_for_worker();

protected:
    /// Makes the mixin with no worker thread.
    BackgroundWorker() = default;
    /// Cancels the job and waits for the worker thread, if the object did not stop it.
    ~BackgroundWorker();

    /// Runs a job on the worker thread. It waits for the previous job first, then clears the cancel flag. The job must
    /// not throw an exception.
    void run_worker(std::function<void()> job);
    /// Asks the job to stop and waits for the worker thread.
    void stop_worker();
    /// Stops the job: sets the cancel flag and wakes a job that waits in wait_for_user(). It does not wait.
    void cancel_job();

    /// On the worker thread: waits until another thread calls resume_job(), for example when the user has put the next
    /// disc in the drive. It gives true to go on, and false when the job is cancelled.
    [[nodiscard]] bool wait_for_user();
    /// Lets a job that waits in wait_for_user() go on. A call before the wait is kept for it.
    void resume_job();

    std::atomic<bool> cancel_{false};  ///< Asks the job to stop. The job reads it.

private:
    std::thread worker_;
    std::mutex gate_mutex_;         // Guards resumed_.
    std::condition_variable gate_;  // Wakes wait_for_user().
    bool resumed_{false};           // resume_job() was called and no wait has used it yet.
};

}  // namespace dc
