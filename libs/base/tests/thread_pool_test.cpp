// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/thread_pool.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <stdexcept>
#include <vector>

using dc::usize;

namespace {

/// Gives the square of a number. Used as a job.
int square(int n) {
    return n * n;
}

/// Checks that the futures give the return values of the jobs.
TEST(ThreadPool, ReturnsValues) {
    dc::ThreadPool pool(4);
    EXPECT_EQ(pool.thread_count(), 4U);
    std::vector<std::future<int>> results;
    for (int i = 0; i < 100; ++i) {
        results.push_back(pool.submit([i] { return square(i); }));
    }
    for (int i = 0; i < 100; ++i) {
        EXPECT_EQ(results[static_cast<usize>(i)].get(), i * i);
    }
}

/// Checks that wait_idle returns after all jobs have run.
TEST(ThreadPool, WaitIdle) {
    dc::ThreadPool pool(3);
    std::atomic<int> done{0};
    for (int i = 0; i < 500; ++i) {
        (void)pool.submit([&done] { done.fetch_add(1); });
    }
    pool.wait_idle();
    EXPECT_EQ(done.load(), 500);
}

/// Checks that an exception in a job reaches its future.
TEST(ThreadPool, PassesExceptions) {
    dc::ThreadPool pool(1);
    auto f = pool.submit([]() -> int { throw std::runtime_error("bad file"); });
    EXPECT_THROW((void)f.get(), std::runtime_error);
}

/// Checks that a thread count of zero starts at least one worker.
TEST(ThreadPool, DefaultThreadCount) {
    const dc::ThreadPool pool;
    EXPECT_GE(pool.thread_count(), 1U);
}

}  // namespace
