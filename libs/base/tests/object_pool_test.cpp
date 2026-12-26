// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/object_pool.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

namespace dc {
namespace {

using namespace std::chrono_literals;
using Pool = ObjectPool<int>;

/// Gives options that count the opened objects and set an object that comes back to 0.
Pool::Options counted(std::atomic<int>& opened) {
    return {[&opened]() -> Result<std::unique_ptr<int>> { return std::make_unique<int>(++opened); },
            [](int& object) { object = 0; }, "All are busy."};
}

/// A pool needs a function and a maximum, and gives the error of the first object.
TEST(ObjectPool, BadOptions) {
    std::atomic<int> opened{0};
    EXPECT_EQ(Pool::create({}, 1).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(Pool::create(counted(opened), 0).error().code, ErrorCode::invalid_argument);
    Pool::Options bad;
    bad.open = []() -> Result<std::unique_ptr<int>> { return fail(ErrorCode::io, "No."); };
    EXPECT_EQ(Pool::create(std::move(bad), 1).error().code, ErrorCode::io);
}

/// The pool opens objects only when they are necessary, up to the maximum, and cleans an object that comes back.
TEST(ObjectPool, LimitsAndCleans) {
    std::atomic<int> opened{0};
    const auto pool = Pool::create(counted(opened), 2).value();
    EXPECT_EQ(pool->open_count(), 1U);
    {
        const auto a = pool->acquire(0ms);
        const auto b = pool->acquire(0ms);
        ASSERT_TRUE(a.ok() && b.ok());
        const auto c = pool->acquire(5ms);
        ASSERT_FALSE(c.ok());
        EXPECT_EQ(c.error().code, ErrorCode::conflict);
        EXPECT_EQ(c.error().message, "All are busy.");
    }
    EXPECT_EQ(opened, 2);
    EXPECT_EQ(*pool->acquire(0ms).value(), 0);
}

/// An object that cannot open does not use a place in the pool.
TEST(ObjectPool, FailedOpenFreesItsPlace) {
    std::atomic<bool> works{true};
    Pool::Options options;
    options.open = [&works]() -> Result<std::unique_ptr<int>> {
        return works ? Result<std::unique_ptr<int>>(std::make_unique<int>(1)) : fail(ErrorCode::io, "No.");
    };
    const auto pool = Pool::create(std::move(options), 2).value();
    const auto first = pool->acquire(0ms);
    works = false;
    EXPECT_EQ(pool->acquire(0ms).error().code, ErrorCode::io);
    works = true;
    EXPECT_TRUE(pool->acquire(0ms).ok());
}

/// Many threads share a small pool, and no object is in two hands.
TEST(ObjectPool, Threads) {
    std::atomic<int> opened{0};
    Pool::Options options = counted(opened);
    options.on_return = {};
    options.open = [&opened]() -> Result<std::unique_ptr<int>> {
        ++opened;
        return std::make_unique<int>(0);
    };
    const auto pool = Pool::create(std::move(options), 3).value();
    std::atomic<bool> shared{false};
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&] {
            for (int i = 0; i < 500; ++i) {
                const auto lease = pool->acquire(10s);
                if (++*lease.value() != 1) {
                    shared = true;
                }
                --*lease.value();
            }
        });
    }
    for (auto& t : threads) {
        t.join();
    }
    EXPECT_FALSE(shared);
    EXPECT_LE(opened, 3);
}

}  // namespace
}  // namespace dc
