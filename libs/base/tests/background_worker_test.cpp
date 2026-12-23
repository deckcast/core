// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the worker thread mixin.

#include <deckcast/base/background_worker.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <thread>

namespace dc {
namespace {

/// An object with a worker thread. It makes the functions of the mixin public.
class Worker : public BackgroundWorker {
public:
    using BackgroundWorker::cancel_;
    using BackgroundWorker::cancel_job;
    using BackgroundWorker::resume_job;
    using BackgroundWorker::run_worker;
    using BackgroundWorker::stop_worker;
    using BackgroundWorker::wait_for_user;
};

/// Checks that jobs run one after the other on a different thread.
TEST(BackgroundWorker, RunsJobsInOrder) {
    Worker w;
    int steps = 0;
    std::thread::id id;
    w.run_worker([&] {
        id = std::this_thread::get_id();
        steps = 1;
    });
    w.run_worker([&] { steps = steps * 10 + 2; });
    w.wait_for_worker();
    EXPECT_EQ(steps, 12);
    EXPECT_NE(id, std::this_thread::get_id());
}

/// Checks that stop_worker ends a job that reads the flag, and that the next job starts with a clear flag.
TEST(BackgroundWorker, CancelsAJob) {
    Worker w;
    w.run_worker([&] {
        while (!w.cancel_) {
            std::this_thread::yield();
        }
    });
    w.stop_worker();
    EXPECT_TRUE(w.cancel_);
    bool clear = false;
    w.run_worker([&] { clear = !w.cancel_; });
    w.wait_for_worker();
    EXPECT_TRUE(clear);
}

/// Checks that a job waits for the user, that a call before the wait counts, and that a cancel ends the wait.
TEST(BackgroundWorker, WaitsForTheUser) {
    Worker w;
    std::atomic<int> discs{0};
    std::atomic<bool> go_on{true};
    w.run_worker([&] {
        while (w.wait_for_user()) {
            ++discs;
        }
        go_on = false;
    });
    w.resume_job();
    while (discs < 1) {
        std::this_thread::yield();
    }
    w.resume_job();
    while (discs < 2) {
        std::this_thread::yield();
    }
    w.cancel_job();
    w.wait_for_worker();
    EXPECT_EQ(discs, 2);
    EXPECT_FALSE(go_on);
}

/// Checks that the destructor ends a job that waits.
TEST(BackgroundWorker, DestructorEndsAWait) {
    std::atomic<bool> result{true};
    {
        Worker w;
        w.run_worker([&] { result = w.wait_for_user(); });
    }
    EXPECT_FALSE(result);
}

}  // namespace
}  // namespace dc
